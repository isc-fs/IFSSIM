#include "UI/FSDSRunnerLink.h"

#include "Dom/JsonObject.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

#if PLATFORM_WINDOWS
#include "Windows/AllowWindowsPlatformTypes.h"
#include <windows.h>
#include "Windows/HideWindowsPlatformTypes.h"
#else
#include <fcntl.h>
#include <stdio.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

// Always qualified: the UI files share unity blobs.
namespace RunnerLinkUi
{
	constexpr double EveryS = 1.0;
	constexpr double StaleS = 15.0;   // the agent rewrites queue.json every 2 s
	constexpr double OtherSimS = 10.0;   // another sim rewrites sim.json every second while it runs

	FString Str(const TSharedPtr<FJsonObject>& O, const TCHAR* Key)
	{
		FString S;
		O->TryGetStringField(Key, S);
		return S;
	}

	// sim.json as it is, if another sim on this PC wrote it (null: ours, none or unreadable).
	TSharedPtr<FJsonObject> OtherSims(const FString& Path)
	{
		FString Text;
		TSharedPtr<FJsonObject> Doc;
		uint32 Pid = 0;
		if (!FFileHelper::LoadFileToString(Text, *Path) || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Doc)
			|| !Doc.IsValid() || !Doc->TryGetNumberField(TEXT("pid"), Pid) || Pid == FPlatformProcess::GetCurrentProcessId()) return nullptr;
		return Doc;
	}

	// Renamed into place: the agent never reads half of it.
	void Replace(const FString& Path, const FString& Text)
	{
		const FString Tmp = FString::Printf(TEXT("%s.%u.tmp"), *Path, FPlatformProcess::GetCurrentProcessId());
		if (!FFileHelper::SaveStringToFile(Text, *Tmp, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM)) return;
#if PLATFORM_WINDOWS
		const bool bMoved = MoveFileExW(*Tmp, *Path, MOVEFILE_REPLACE_EXISTING) != 0;
#else
		const bool bMoved = rename(TCHAR_TO_UTF8(*Tmp), TCHAR_TO_UTF8(*Path)) == 0;
#endif
		if (!bMoved) IFileManager::Get().Delete(*Tmp, false, false, true);   // busy: the next write has it
	}
}

FFSDSRunnerLink& FFSDSRunnerLink::Get()
{
	static FFSDSRunnerLink Link;
	return Link;
}

FString FFSDSRunnerLink::DataDir()
{
	const FString Set = FPlatformMisc::GetEnvironmentVariable(TEXT("IFS_RUNNER_DATA"));
	if (!Set.IsEmpty()) return Set;
	// Where the agent puts it: ~/.local/share/ifs-runner, on Windows too.
	const FString Home = FPlatformMisc::GetEnvironmentVariable(PLATFORM_WINDOWS ? TEXT("USERPROFILE") : TEXT("HOME"));
	return Home.IsEmpty() ? FString() : FPaths::Combine(Home, TEXT(".local/share/ifs-runner"));
}

FString FFSDSRunnerLink::LockPath() const
{
	const FString Set = FPlatformMisc::GetEnvironmentVariable(TEXT("SESSION_LOCK"));
	if (!Set.IsEmpty()) return Set;
	if (!Lock.IsEmpty()) return Lock;
#if PLATFORM_WINDOWS
	const FString Dir = DataDir();
	return Dir.IsEmpty() || !IFileManager::Get().DirectoryExists(*Dir) ? FString() : FPaths::Combine(Dir, TEXT("ifssim-session.lock"));
#else
	return TEXT("/var/tmp/ifssim-session.lock");
#endif
}

void FFSDSRunnerLink::Tick(bool bNow)
{
	const double Now = FPlatformTime::Seconds();
	if (!bNow && Now < NextAt) return;
	NextAt = Now + RunnerLinkUi::EveryS;
	Read();
	Write();
}

void FFSDSRunnerLink::Read()
{
	const FString Path = FPaths::Combine(DataDir(), TEXT("queue.json"));
	const FDateTime Written = IFileManager::Get().GetTimeStamp(*Path);
	bSetUp = Written != FDateTime::MinValue();
	if (!bSetUp)
	{
		bAlive = false;
		List.Reset();
		Shown.Reset();
		return;
	}
	bAlive = (FDateTime::UtcNow() - Written).GetTotalSeconds() < RunnerLinkUi::StaleS;

	FString Text;
	TSharedPtr<FJsonObject> Doc;
	// half-written or busy: keep what was read last
	if (!FFileHelper::LoadFileToString(Text, *Path) || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Doc) || !Doc.IsValid()) return;
	Name = RunnerLinkUi::Str(Doc, TEXT("runner"));
	BenchwebUrl = RunnerLinkUi::Str(Doc, TEXT("url"));
	Lock = RunnerLinkUi::Str(Doc, TEXT("lock"));
	FString Key = FString::Printf(TEXT("%d|%s|"), bAlive, *Name);
	List.Reset();
	const TArray<TSharedPtr<FJsonValue>>* Jobs = nullptr;
	if (Doc->TryGetArrayField(TEXT("jobs"), Jobs))
	{
		for (const TSharedPtr<FJsonValue>& V : *Jobs)
		{
			const TSharedPtr<FJsonObject>* O = nullptr;
			if (!V.IsValid() || !V->TryGetObject(O)) continue;
			FJob J;
			(*O)->TryGetNumberField(TEXT("id"), J.Id);
			J.Label = RunnerLinkUi::Str(*O, TEXT("label"));
			J.Type = RunnerLinkUi::Str(*O, TEXT("type"));
			J.State = RunnerLinkUi::Str(*O, TEXT("state"));
			J.Who = RunnerLinkUi::Str(*O, TEXT("who"));
			J.Created = RunnerLinkUi::Str(*O, TEXT("created_at"));
			J.Error = RunnerLinkUi::Str(*O, TEXT("error"));
			J.Log = RunnerLinkUi::Str(*O, TEXT("log"));
			J.Dir = RunnerLinkUi::Str(*O, TEXT("dir"));
			// a stopped agent's last word isn't what is going on now
			if (bAlive) J.Phase = RunnerLinkUi::Str(*O, TEXT("phase"));
			if (J.Label.IsEmpty()) J.Label = J.Type;
			const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
			if ((*O)->TryGetArrayField(TEXT("squares"), A)) for (const auto& S : *A) J.Squares.Add(S->AsBool());
			if ((*O)->TryGetArrayField(TEXT("runs"), A))
			{
				for (const TSharedPtr<FJsonValue>& RV : *A)
				{
					const TSharedPtr<FJsonObject>* RO = nullptr;
					if (!RV.IsValid() || !RV->TryGetObject(RO)) continue;
					FRun R;
					R.Scenario = RunnerLinkUi::Str(*RO, TEXT("scenario"));
					R.Outcome = RunnerLinkUi::Str(*RO, TEXT("outcome"));
					(*RO)->TryGetBoolField(TEXT("finished"), R.bFinished);
					double N = 0.0;
					R.Seed = (*RO)->TryGetNumberField(TEXT("seed"), N) ? FString::FromInt((int32)N) : FString(TEXT("-"));
					R.BestLap = (*RO)->TryGetNumberField(TEXT("best_lap"), N) && N > 0.0 ? FString::Printf(TEXT("%.3f s"), N) : FString(TEXT("-"));
					R.Cones = (*RO)->TryGetNumberField(TEXT("cones"), N) ? FString::FromInt((int32)N) : FString(TEXT("-"));
					J.Runs.Add(MoveTemp(R));
				}
			}
			Key += FString::Printf(TEXT("%d:%s:%s:%s:%d:%d;"), J.Id, *J.State, *J.Phase, *J.Error, J.Squares.Num(), J.Runs.Num());
			List.Add(MoveTemp(J));
		}
	}
	Shown = Key;
}

FString FFSDSRunnerLink::SimFile()
{
	return FPaths::Combine(DataDir(), TEXT("sim.json"));
}

void FFSDSRunnerLink::Write() const
{
	const FString Dir = DataDir();
	// no runner on this PC: nobody to tell
	if (Dir.IsEmpty() || !IFileManager::Get().DirectoryExists(*Dir)) return;
	const FString Path = SimFile();
	// A second sim with nothing to say leaves the first one's "driving" or "paused" alone.
	if (!IsHolding() && !bPaused
		&& (FDateTime::UtcNow() - IFileManager::Get().GetTimeStamp(*Path)).GetTotalSeconds() < RunnerLinkUi::OtherSimS)
	{
		const TSharedPtr<FJsonObject> Other = RunnerLinkUi::OtherSims(Path);
		bool bTheirs = false, bTheirPause = false;
		if (Other.IsValid())
		{
			Other->TryGetBoolField(TEXT("driving"), bTheirs);
			Other->TryGetBoolField(TEXT("pause_team_jobs"), bTheirPause);
		}
		if (bTheirs || bTheirPause) return;
	}
	RunnerLinkUi::Replace(Path, FString::Printf(TEXT("{\"driving\": %s, \"pause_team_jobs\": %s, \"pid\": %u}"),
		IsHolding() ? TEXT("true") : TEXT("false"), bPaused ? TEXT("true") : TEXT("false"), FPlatformProcess::GetCurrentProcessId()));
}

const FFSDSRunnerLink::FJob* FFSDSRunnerLink::Using() const
{
	return List.FindByPredicate([](const FJob& J) { return J.Phase == TEXT("running"); });
}

bool FFSDSRunnerLink::IsJobWaiting() const
{
	// held before it starts, or started and waiting for the lock
	return List.ContainsByPredicate([](const FJob& J) { return J.Phase == TEXT("held") || J.Phase == TEXT("preparing"); });
}

FString FFSDSRunnerLink::Describe(const FJob& Job)
{
	return Job.Who.IsEmpty() ? Job.Label : Job.Label + TEXT(", from ") + Job.Who;
}

void FFSDSRunnerLink::SetPaused(bool bInPaused)
{
	bPaused = bInPaused;
	Write();
}

bool FFSDSRunnerLink::IsHolding() const
{
#if PLATFORM_WINDOWS
	return Handle != nullptr;
#else
	return Fd >= 0;
#endif
}

bool FFSDSRunnerLink::Hold(FString& Why)
{
	if (IsHolding()) return true;
	Tick(true);   // the freshest word on who has it
	const FString Path = LockPath();
	if (Path.IsEmpty()) return true;
	bool bBusy = false;
#if PLATFORM_WINDOWS
	// the agent's msvcrt lock: the file's first byte
	HANDLE H = CreateFileW(*Path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (H != INVALID_HANDLE_VALUE)
	{
		OVERLAPPED At = {};
		if (LockFileEx(H, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &At)) Handle = H;
		else
		{
			bBusy = true;
			CloseHandle(H);
		}
	}
#else
	// Without O_CREAT first: Linux refuses it on another user's file in /var/tmp.
	// Close-on-exec: docker and friends must not inherit the lock.
	const FTCHARToUTF8 Utf(*Path);
	int F = open(Utf.Get(), O_WRONLY | O_APPEND | O_CLOEXEC);
	if (F < 0)
	{
		const mode_t Old = umask(0);
		F = open(Utf.Get(), O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0664);
		umask(Old);
	}
	if (F >= 0)
	{
		if (flock(F, LOCK_EX | LOCK_NB) == 0) Fd = F;
		else
		{
			bBusy = true;
			close(F);
		}
	}
#endif
	// a lock file that can't be opened doesn't stop the sim
	if (bBusy)
	{
		const FJob* Job = Using();
		Why = Job ? FString::Printf(TEXT("A team job is using this PC (%s): drive when it has finished."), *Describe(*Job))
			: FString(TEXT("Something else is using the sim (a benchmark, a team job or a CI run): drive when it has finished."));
		return false;
	}
	Write();
	return true;
}

void FFSDSRunnerLink::Release()
{
	if (!IsHolding()) return;
#if PLATFORM_WINDOWS
	CloseHandle((HANDLE)Handle);
	Handle = nullptr;
#else
	close(Fd);
	Fd = -1;
#endif
	Write();
}

void FFSDSRunnerLink::Shutdown()
{
	Release();
	// Ours only: a sim that wrote nothing, or a second one closing, leaves the file.
	const FString Path = SimFile();
	FString Text;
	if (!DataDir().IsEmpty() && FFileHelper::LoadFileToString(Text, *Path)
		&& Text.Contains(FString::Printf(TEXT("\"pid\": %u}"), FPlatformProcess::GetCurrentProcessId())))
	{
		IFileManager::Get().Delete(*Path, false, false, true);
	}
}
