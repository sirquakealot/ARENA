#include "QLMapDownload.h"

#include "Async/Async.h"
#include "Common/TcpSocketBuilder.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformProcess.h"
#include "HAL/Runnable.h"
#include "HAL/RunnableThread.h"
#include "Misc/CoreDelegates.h"
#include "Misc/Crc.h"
#include "Misc/Paths.h"
#include "QLCore.h"
#include "QLDiag.h"
#include "QLQuakeFS.h"
#include "SocketSubsystem.h"
#include "Sockets.h"

namespace
{
	TAutoConsoleVariable<int32> CVarAllowDownload(TEXT("sv_allowDownload"), 1,
		TEXT("Server: players that lack the current map get it from this server (map packs and loose .bsp in baseq3, never pak00.pk3)."));
	TAutoConsoleVariable<int32> CVarDlRate(TEXT("sv_dlRate"), 0, TEXT("Server: map download speed per player in KB/s (0 = as fast as the line allows)."));
	TAutoConsoleVariable<int32> CVarDlMaxMB(TEXT("sv_dlMaxMB"), 2048, TEXT("Server: largest file that is sent (MB)."));

	constexpr int32 DownloadChunkBytes = 64 * 1024;

	bool IsSafeName(const FString& Name, bool bFile)
	{
		if (Name.IsEmpty() || Name.Len() > 120 || Name.StartsWith(TEXT(".")))
		{
			return false;
		}
		for (const TCHAR C : Name)
		{
			const bool bOk = FChar::IsAlnum(C) || C == TEXT('_') || C == TEXT('-') || C == TEXT('.') || (bFile && (C == TEXT(' ') || C == TEXT('(') || C == TEXT(')')));
			if (!bOk)
			{
				return false;
			}
		}
		return true;
	}

	bool SendAll(FSocket* Socket, const uint8* Data, int32 Count)
	{
		while (Count > 0)
		{
			int32 Sent = 0;
			if (!Socket->Send(Data, Count, Sent) || Sent <= 0)
			{
				if (!Socket->Wait(ESocketWaitConditions::WaitForWrite, FTimespan::FromSeconds(20)))
				{
					return false;
				}
				continue;
			}
			Data += Sent;
			Count -= Sent;
		}
		return true;
	}

	bool SendText(FSocket* Socket, const FString& Text)
	{
		const FTCHARToUTF8 Utf8(*Text);
		return SendAll(Socket, reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length());
	}

	// one line up to '\n' (at most 512 bytes), waiting at most Seconds
	bool ReadLine(FSocket* Socket, FString& Out, double Seconds)
	{
		TArray<uint8> Bytes;
		const double End = FPlatformTime::Seconds() + Seconds;
		while (FPlatformTime::Seconds() < End && Bytes.Num() < 512)
		{
			if (!Socket->Wait(ESocketWaitConditions::WaitForRead, FTimespan::FromMilliseconds(200)))
			{
				continue;
			}
			uint8 Byte = 0;
			int32 Read = 0;
			if (!Socket->Recv(&Byte, 1, Read) || Read == 0)
			{
				return false; // closed
			}
			if (Byte == '\n')
			{
				Bytes.Add(0);
				Out = UTF8_TO_TCHAR(reinterpret_cast<const char*>(Bytes.GetData()));
				Out.TrimStartAndEndInline();
				return true;
			}
			Bytes.Add(Byte);
		}
		return false;
	}

	uint32 FileCrc(const FString& Path, int64& OutSize)
	{
		// the same pack is asked for by every player: remember the CRC per path, size and date
		struct FEntry { int64 Size; FDateTime Stamp; uint32 Crc; };
		static FCriticalSection CacheLock;
		static TMap<FString, FEntry> Cache;
		const FDateTime Stamp = IFileManager::Get().GetTimeStamp(*Path);
		OutSize = IFileManager::Get().FileSize(*Path);
		{
			FScopeLock Guard(&CacheLock);
			if (const FEntry* E = Cache.Find(Path); E && E->Size == OutSize && E->Stamp == Stamp)
			{
				return E->Crc;
			}
		}
		uint32 Crc = 0;
		TUniquePtr<FArchive> Reader(IFileManager::Get().CreateFileReader(*Path));
		if (!Reader)
		{
			OutSize = -1;
			return 0;
		}
		TArray<uint8> Buffer;
		Buffer.SetNumUninitialized(DownloadChunkBytes);
		int64 Left = OutSize;
		while (Left > 0)
		{
			const int32 Part = static_cast<int32>(FMath::Min<int64>(Left, DownloadChunkBytes));
			Reader->Serialize(Buffer.GetData(), Part);
			Crc = FCrc::MemCrc32(Buffer.GetData(), Part, Crc);
			Left -= Part;
		}
		FScopeLock Guard(&CacheLock);
		Cache.Add(Path, FEntry{ OutSize, Stamp, Crc });
		return Crc;
	}

	// ---- server ---------------------------------------------------------------------------------------------

	void ServeOne(FSocket* Socket, FString Peer)
	{
		FString Request;
		if (ReadLine(Socket, Request, 10.0))
		{
			TArray<FString> Words;
			Request.ParseIntoArrayWS(Words);
			const FString Map = Words.Num() >= 3 ? Words[2].ToLower() : FString();
			if (Words.Num() < 3 || Words[0] != TEXT("ARENADL") || !IsSafeName(Map, false))
			{
				SendText(Socket, TEXT("NO bad request\n"));
			}
			else if (CVarAllowDownload.GetValueOnAnyThread() == 0)
			{
				SendText(Socket, TEXT("NO downloads are switched off on this server (sv_allowDownload 0)\n"));
			}
			else
			{
				const FString Path = FQLQuakeFS::Get().MapSourceFile(Map);
				int64 Size = -1;
				const uint32 Crc = Path.IsEmpty() ? 0 : FileCrc(Path, Size);
				if (Path.IsEmpty())
				{
					SendText(Socket, FString::Printf(TEXT("NO %s is a Quake Live map - copy pak00.pk3 from your Quake Live (steamapps/common/Quake Live/baseq3) into the game's baseq3 folder\n"), *Map));
				}
				else if (Size < 0 || Size > static_cast<int64>(CVarDlMaxMB.GetValueOnAnyThread()) * 1024 * 1024)
				{
					SendText(Socket, FString::Printf(TEXT("NO the file of %s is too large or unreadable\n"), *Map));
				}
				else
				{
					const FString File = FPaths::GetCleanFilename(Path);
					QLDiag::Echo(FString::Printf(TEXT("QLDL sending %s (%s, %.1f MB) to %s"), *Map, *File, Size / 1048576.0, *Peer));
					bool bOk = SendText(Socket, FString::Printf(TEXT("OK %lld %u %s\n"), Size, Crc, *File));
					TUniquePtr<FArchive> Reader(IFileManager::Get().CreateFileReader(*Path));
					TArray<uint8> Buffer;
					Buffer.SetNumUninitialized(DownloadChunkBytes);
					int64 Left = Size;
					const double Start = FPlatformTime::Seconds();
					int64 Sent = 0;
					while (bOk && Reader && Left > 0)
					{
						const int32 Part = static_cast<int32>(FMath::Min<int64>(Left, DownloadChunkBytes));
						Reader->Serialize(Buffer.GetData(), Part);
						bOk = SendAll(Socket, Buffer.GetData(), Part);
						Left -= Part;
						Sent += Part;
						// sv_dlRate: keep the average at or below the limit
						if (const int32 Rate = CVarDlRate.GetValueOnAnyThread(); Rate > 0)
						{
							const double Due = Start + Sent / (Rate * 1024.0);
							const double Wait = Due - FPlatformTime::Seconds();
							if (Wait > 0.0)
							{
								FPlatformProcess::Sleep(static_cast<float>(FMath::Min(Wait, 1.0)));
							}
						}
					}
					QLDiag::Echo(FString::Printf(TEXT("QLDL %s to %s: %s after %.1f s"), *Map, *Peer, bOk && Left == 0 ? TEXT("done") : TEXT("broken off"),
						FPlatformTime::Seconds() - Start));
				}
			}
		}
		Socket->Close();
		ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM)->DestroySocket(Socket);
	}

	class FDlServer : public FRunnable
	{
	public:
		FSocket* Listen = nullptr;
		int32 Port = 0;
		FThreadSafeBool bStop = false;

		virtual uint32 Run() override
		{
			while (!bStop)
			{
				bool bPending = false;
				if (Listen->HasPendingConnection(bPending) && bPending)
				{
					TSharedRef<FInternetAddr> From = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM)->CreateInternetAddr();
					if (FSocket* Client = Listen->Accept(*From, TEXT("QLMapDownloadClient")))
					{
						const FString Peer = From->ToString(true);
						Async(EAsyncExecution::Thread, [Client, Peer]() { ServeOne(Client, Peer); });
					}
					continue;
				}
				FPlatformProcess::Sleep(0.05f);
			}
			return 0;
		}
	};

	FDlServer* Server = nullptr;
	FRunnableThread* ServerThread = nullptr;

	// ---- client ---------------------------------------------------------------------------------------------

	struct FClientState
	{
		FCriticalSection Lock;
		FString Map;
		FString Error;
		double ErrorUntil = 0.0;
		TAtomic<int64> Done{ 0 };
		TAtomic<int64> Total{ 0 };
		TAtomic<bool> bBusy{ false };
	};

	FClientState& ClientState()
	{
		static FClientState S;
		return S;
	}

	// the download itself (worker thread); empty = ok
	FString Fetch(const FString& HostAndPort, const FString& Map)
	{
		FClientState& S = ClientState();
		ISocketSubsystem* Sockets = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM);
		FString Host = HostAndPort, PortText;
		if (!HostAndPort.Split(TEXT(":"), &Host, &PortText, ESearchCase::IgnoreCase, ESearchDir::FromEnd))
		{
			PortText = TEXT("7777");
		}
		TSharedPtr<FInternetAddr> Addr = Sockets->GetAddressFromString(Host);
		if (!Addr.IsValid())
		{
			FAddressInfoResult Info = Sockets->GetAddressInfo(*Host, nullptr, EAddressInfoFlags::Default, NAME_None);
			if (Info.Results.Num() > 0)
			{
				Addr = Info.Results[0].Address;
			}
		}
		if (!Addr.IsValid())
		{
			return TEXT("server address unknown: ") + HostAndPort;
		}
		Addr->SetPort(FCString::Atoi(*PortText));
		FSocket* Socket = Sockets->CreateSocket(NAME_Stream, TEXT("QLMapDownload"), Addr->GetProtocolType());
		if (!Socket)
		{
			return TEXT("no socket");
		}
		ON_SCOPE_EXIT { Socket->Close(); Sockets->DestroySocket(Socket); };
		Socket->SetNonBlocking(false);
		if (!Socket->Connect(*Addr))
		{
			return FString::Printf(TEXT("the server does not answer on TCP %s (download port closed?)"), *PortText);
		}
		if (!SendText(Socket, FString::Printf(TEXT("ARENADL 1 %s\n"), *Map)))
		{
			return TEXT("request could not be sent");
		}
		FString Header;
		if (!ReadLine(Socket, Header, 120.0)) // the server may compute the CRC of a big pack first
		{
			return TEXT("no answer from the server");
		}
		if (Header.StartsWith(TEXT("NO ")))
		{
			return Header.RightChop(3);
		}
		// OK <bytes> <crc> <file name with spaces>
		TArray<FString> Words;
		Header.ParseIntoArrayWS(Words);
		if (Words.Num() < 4 || Words[0] != TEXT("OK"))
		{
			return TEXT("unknown answer: ") + Header.Left(80);
		}
		const int64 Size = FCString::Atoi64(*Words[1]);
		const uint32 Crc = static_cast<uint32>(FCString::Strtoui64(*Words[2], nullptr, 10));
		FString File = Header;
		for (int32 I = 0; I < 3; ++I)
		{
			File = File.TrimStart();
			int32 Space = INDEX_NONE;
			File.FindChar(TEXT(' '), Space);
			File = Space == INDEX_NONE ? FString() : File.RightChop(Space + 1);
		}
		File = FPaths::GetCleanFilename(File.TrimStartAndEnd());
		const bool bPk3 = File.EndsWith(TEXT(".pk3"), ESearchCase::IgnoreCase);
		const bool bBsp = File.EndsWith(TEXT(".bsp"), ESearchCase::IgnoreCase);
		if (!IsSafeName(File, true) || (!bPk3 && !bBsp) || Size <= 0)
		{
			return TEXT("refused file name from the server: ") + File.Left(80);
		}
		// pak*.pk3 would count as Quake Live's own pak (always active): the download keeps its own name space
		if (File.StartsWith(TEXT("pak"), ESearchCase::IgnoreCase))
		{
			File = TEXT("dl_") + File;
		}
		const FString Dir = bBsp ? FQLQuakeFS::ProjectBaseDir() / TEXT("maps") : FQLQuakeFS::ProjectBaseDir();
		FString Target = Dir / File;
		if (IFileManager::Get().FileSize(*Target) >= 0)
		{
			int64 Have = 0;
			if (FileCrc(Target, Have) == Crc && Have == Size)
			{
				return FString(); // the same file is there already (the map list was stale)
			}
			Target = Dir / (TEXT("dl_") + File); // another file of that name: keep it, take ours next to it
		}
		IFileManager::Get().MakeDirectory(*Dir, true);
		const FString Part = Target + TEXT(".part");
		TUniquePtr<FArchive> Writer(IFileManager::Get().CreateFileWriter(*Part));
		if (!Writer)
		{
			return TEXT("cannot write ") + Part;
		}
		S.Total = Size;
		S.Done = 0;
		TArray<uint8> Buffer;
		Buffer.SetNumUninitialized(DownloadChunkBytes);
		uint32 Got = 0;
		int64 Left = Size;
		double LastData = FPlatformTime::Seconds();
		while (Left > 0)
		{
			if (!Socket->Wait(ESocketWaitConditions::WaitForRead, FTimespan::FromMilliseconds(500)))
			{
				if (FPlatformTime::Seconds() - LastData > 30.0)
				{
					Writer.Reset();
					IFileManager::Get().Delete(*Part);
					return TEXT("the download stalled (30 s without data)");
				}
				continue;
			}
			int32 Read = 0;
			if (!Socket->Recv(Buffer.GetData(), static_cast<int32>(FMath::Min<int64>(Left, DownloadChunkBytes)), Read) || Read <= 0)
			{
				Writer.Reset();
				IFileManager::Get().Delete(*Part);
				return TEXT("the server closed the download");
			}
			LastData = FPlatformTime::Seconds();
			Writer->Serialize(Buffer.GetData(), Read);
			Got = FCrc::MemCrc32(Buffer.GetData(), Read, Got);
			Left -= Read;
			S.Done = Size - Left;
		}
		Writer.Reset();
		if (Got != Crc)
		{
			IFileManager::Get().Delete(*Part);
			return TEXT("the file arrived damaged (CRC)");
		}
		if (!IFileManager::Get().Move(*Target, *Part, true))
		{
			return TEXT("cannot rename ") + Part;
		}
		QLDiag::Echo(FString::Printf(TEXT("QLDL %s: %s saved (%.1f MB)"), *Map, *Target, Size / 1048576.0));
		return FString();
	}
}

namespace QLMapDownload
{
	void StartServer(int32 Port)
	{
		if (Server && Server->Port == Port)
		{
			return;
		}
		StopServer();
		FSocket* Listen = FTcpSocketBuilder(TEXT("QLMapDownloadServer")).AsReusable().AsNonBlocking().BoundToPort(Port).Listening(16).Build();
		if (!Listen)
		{
			QLDiag::Line(FString::Printf(TEXT("QLDL !! TCP %d is taken: map download is off on this server"), Port));
			return;
		}
		Server = new FDlServer();
		Server->Listen = Listen;
		Server->Port = Port;
		ServerThread = FRunnableThread::Create(Server, TEXT("QLMapDownloadServer"));
		QLDiag::Line(FString::Printf(TEXT("QLDL map download on TCP %d (sv_allowDownload %d)"), Port, CVarAllowDownload.GetValueOnGameThread()));
		static bool bHooked = false;
		if (!bHooked)
		{
			bHooked = true;
			FCoreDelegates::OnPreExit.AddStatic(&StopServer);
		}
	}

	void StopServer()
	{
		if (!Server)
		{
			return;
		}
		Server->bStop = true;
		if (ServerThread)
		{
			ServerThread->WaitForCompletion();
			delete ServerThread;
			ServerThread = nullptr;
		}
		Server->Listen->Close();
		ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM)->DestroySocket(Server->Listen);
		delete Server;
		Server = nullptr;
	}

	void Request(const FString& HostAndPort, const FString& MapName, TFunction<void(bool, const FString&)> OnDone)
	{
		FClientState& S = ClientState();
		if (S.bBusy)
		{
			return;
		}
		S.bBusy = true;
		{
			FScopeLock Guard(&S.Lock);
			S.Map = MapName;
			S.Error.Reset();
		}
		S.Done = 0;
		S.Total = 0;
		QLDiag::Line(FString::Printf(TEXT("QLDL the map %s is missing: downloading it from %s"), *MapName, *HostAndPort));
		Async(EAsyncExecution::Thread, [HostAndPort, MapName, OnDone]()
		{
			const FString Error = Fetch(HostAndPort, MapName);
			AsyncTask(ENamedThreads::GameThread, [Error, MapName, OnDone]()
			{
				FClientState& S = ClientState();
				{
					FScopeLock Guard(&S.Lock);
					S.Error = Error;
					S.ErrorUntil = FPlatformTime::Seconds() + 30.0;
				}
				S.bBusy = false;
				if (!Error.IsEmpty())
				{
					QLDiag::Line(FString::Printf(TEXT("QLDL !! %s could not be downloaded: %s"), *MapName, *Error));
				}
				else
				{
					FQLQuakeFS::Get().Reset(); // the new pack is seen from now on
				}
				OnDone(Error.IsEmpty(), Error);
			});
		});
	}

	bool IsDownloading()
	{
		return ClientState().bBusy;
	}

	FString StatusText()
	{
		FClientState& S = ClientState();
		FScopeLock Guard(&S.Lock);
		if (S.bBusy)
		{
			const int64 Total = S.Total;
			const int64 Done = S.Done;
			return Total > 0 ? FString::Printf(TEXT("Downloading map %s from the server: %d %% (%.1f of %.1f MB)"), *S.Map,
				static_cast<int32>(Done * 100 / FMath::Max<int64>(Total, 1)), Done / 1048576.0, Total / 1048576.0)
				: FString::Printf(TEXT("Downloading map %s from the server ..."), *S.Map);
		}
		if (!S.Error.IsEmpty() && FPlatformTime::Seconds() < S.ErrorUntil)
		{
			return FString::Printf(TEXT("Map %s could not be downloaded: %s"), *S.Map, *S.Error);
		}
		return FString();
	}
}
