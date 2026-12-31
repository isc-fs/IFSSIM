#include "UI/FSDSRunnerSetup.h"

#include "HAL/FileManager.h"
#include "HAL/PlatformMisc.h"
#include "Internationalization/Regex.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "UI/FSDSMissionControlClient.h"

namespace RunnerSetup
{
	static const TCHAR* GitHubDevice = TEXT("https://github.com/login/device");

	static FString Home(const TCHAR* Rest)
	{
		return FPaths::Combine(FPlatformMisc::GetEnvironmentVariable(TEXT("USERPROFILE")), Rest);
	}

	static FString ConfigFile() { return Home(TEXT(".config/ifs-runner/runner.json")); }

	static int32 RunnerId()
	{
		FString Text;
		TSharedPtr<FJsonObject> O;
		if (!FFileHelper::LoadFileToString(Text, *ConfigFile())) return 0;
		if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), O) || !O.IsValid()) return 0;
		int32 Id = 0;
		O->TryGetNumberField(TEXT("runner_id"), Id);
		return Id;
	}

	static FString Match(const FString& Pattern, const FString& In)
	{
		FRegexMatcher M(FRegexPattern(Pattern), In);
		return M.FindNext() ? M.GetCaptureGroup(1) : FString();
	}
}

FFSDSRunnerSetup& FFSDSRunnerSetup::Get()
{
	static FFSDSRunnerSetup Instance;
	return Instance;
}

bool FFSDSRunnerSetup::IsRunner()
{
	return IFileManager::Get().FileExists(*RunnerSetup::ConfigFile());
}

void FFSDSRunnerSetup::Install(const TSharedPtr<FFSDSMissionControlClient>& Client)
{
	if (bBusy || !Client.IsValid()) return;
	ApplyWith = Client;
	bBusy = true;
	bFailed = bRemoving = bOpenedGitHub = false;
	Note = TEXT("Asking the benchweb for an install line...");
	Client->Post(TEXT("/api/bench/benchweb/runner-install"), MakeShared<FJsonObject>(), [this](const FFSDSMcReply& R)
	{
		const TSharedPtr<FJsonObject> O = R.Object();
		FString Line;
		if (!R.Ok() || !O.IsValid() || !O->TryGetStringField(TEXT("windows"), Line))
		{
			Done(R.Reached() ? R.Error : FString(TEXT("Mission Control's backend isn't running")), true);
			return;
		}
		// irm '<url>' | iex: the URL carries the token, so it reaches PowerShell
		// in the environment, not on a command line, and is never shown.
		const FString Url = RunnerSetup::Match(TEXT("'(https?://[^']+)'"), Line);
		if (Url.IsEmpty()) { Done(TEXT("The benchweb's install line isn't one this sim knows."), true); return; }
		FPlatformMisc::SetEnvironmentVar(TEXT("IFS_INSTALL_URL"), *Url);
		// Then the agent's logon task runs without a console window: one that
		// stays open reads as unfinished, and closing it stops the runner.
		Run(TEXT("powershell -NoProfile -NonInteractive -Command \"irm $env:IFS_INSTALL_URL | iex; try { "
			"$e = Join-Path $HOME '.local\\bin\\ifs-runner.exe'; "
			"Set-ScheduledTask -TaskName ifs-runner -Action (New-ScheduledTaskAction -Execute conhost.exe "
			"-Argument ('--headless ' + [char]34 + $e + [char]34 + ' run')) | Out-Null; "
			"Stop-ScheduledTask -TaskName ifs-runner; taskkill /IM ifs-runner.exe /T /F | Out-Null; "
			"Start-ScheduledTask -TaskName ifs-runner } catch { Write-Output $_ }\""));
		FPlatformMisc::SetEnvironmentVar(TEXT("IFS_INSTALL_URL"), TEXT(""));
	});
}

void FFSDSRunnerSetup::Remove(const TSharedPtr<FFSDSMissionControlClient>& Client)
{
	if (bBusy || !Client.IsValid()) return;
	bBusy = bRemoving = true;
	bFailed = false;
	Note = TEXT("Removing this PC from the benchweb...");
	const auto Uninstall = [this]()
	{
		Note = TEXT("Uninstalling the agent...");
		const FString Exe = RunnerSetup::Home(TEXT(".local/bin/ifs-runner.exe"));
		Run(FString::Printf(TEXT("\"%s\" uninstall-service & (py -3 -m pipx uninstall ifs-runner || python -m pipx uninstall ifs-runner)"), *Exe));
	};
	const int32 Id = RunnerSetup::RunnerId();
	if (Id <= 0) { Uninstall(); return; }
	Client->Delete(FString::Printf(TEXT("/api/bench/benchweb/runners/%d"), Id), [this, Uninstall](const FFSDSMcReply& R)
	{
		if (!R.Ok()) { Done(R.Reached() ? R.Error : FString(TEXT("Mission Control's backend isn't running")), true); return; }
		Uninstall();
	});
}

namespace RunnerSetup
{
	static const TCHAR* const Jobs[FFSDSRunnerSetup::NumJobs] = { TEXT("benchmark"), TEXT("vhil_suite"), TEXT("release_build") };
}

void FFSDSRunnerSetup::SetForTeam(const TSharedPtr<FFSDSMissionControlClient>& Client, bool bInTeam)
{
	bTeam = bInTeam;
	Apply(Client);
}

void FFSDSRunnerSetup::SetTakes(const TSharedPtr<FFSDSMissionControlClient>& Client, int32 Job, bool bTake)
{
	bTakes[Job] = bTake;
	Apply(Client);
}

void FFSDSRunnerSetup::Apply(const TSharedPtr<FFSDSMissionControlClient>& Client)
{
	const int32 Id = RunnerSetup::RunnerId();
	if (Id <= 0 || !Client.IsValid()) return;   // applied once registered
	const TSharedPtr<FJsonObject> Body = MakeShared<FJsonObject>();
	Body->SetStringField(TEXT("access"), bTeam ? TEXT("team") : TEXT("owner"));
	TArray<TSharedPtr<FJsonValue>> Types;
	for (int32 i = 0; i < NumJobs; ++i)
		if (bTakes[i]) Types.Add(MakeShared<FJsonValueString>(RunnerSetup::Jobs[i]));
	Body->SetArrayField(TEXT("job_types"), Types);
	Client->Post(FString::Printf(TEXT("/api/bench/benchweb/runners/%d/settings"), Id), Body, [this, Client](const FFSDSMcReply& R)
	{
		if (R.Ok())
		{
			bFailed = false;
			Refresh(Client);
			return;
		}
		Note = R.Reached() ? R.Error : FString(TEXT("Mission Control's backend isn't running"));
		bFailed = true;
		Refresh(Client);   // back to what the benchweb has
	});
}

void FFSDSRunnerSetup::Refresh(const TSharedPtr<FFSDSMissionControlClient>& Client)
{
	const int32 Id = RunnerSetup::RunnerId();
	if (Id <= 0 || bBusy || !Client.IsValid()) return;
	Client->Get(FString::Printf(TEXT("/api/bench/benchweb/runners/%d/settings"), Id), [this](const FFSDSMcReply& R)
	{
		const TSharedPtr<FJsonObject> O = R.Object();
		FString Access;
		const TArray<TSharedPtr<FJsonValue>>* Offers = nullptr;
		if (!R.Ok() || !O.IsValid() || !O->TryGetStringField(TEXT("access"), Access) || !O->TryGetArrayField(TEXT("offers"), Offers)) return;
		bTeam = Access == TEXT("team");
		for (int32 i = 0; i < NumJobs; ++i)
			bTakes[i] = Offers->ContainsByPredicate([i](const TSharedPtr<FJsonValue>& V) { return V->AsString() == RunnerSetup::Jobs[i]; });
		Missing.Reset();
		const TSharedPtr<FJsonObject>* Ready = nullptr;
		if (!O->TryGetObjectField(TEXT("job_types"), Ready)) return;
		for (int32 i = 0; i < NumJobs; ++i)
		{
			const TSharedPtr<FJsonObject>* One = nullptr;
			FString Status, Reason;
			if (!bTakes[i] || !(*Ready)->TryGetObjectField(RunnerSetup::Jobs[i], One)) continue;
			(*One)->TryGetStringField(TEXT("status"), Status);
			(*One)->TryGetStringField(TEXT("reason"), Reason);
			if (Status != TEXT("ready") && !Reason.IsEmpty())
				Missing += FString::Printf(TEXT("%s%s can't run here yet: %s"), Missing.IsEmpty() ? TEXT("") : TEXT("\n"), RunnerSetup::Jobs[i], *Reason);
		}
	});
}

void FFSDSRunnerSetup::Run(const FString& Command)
{
	FString Error;
	if (!Process.Run(FPlatformMisc::GetEnvironmentVariable(TEXT("USERPROFILE")), Command, Error)) { Done(Error, true); return; }
	FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateRaw(this, &FFSDSRunnerSetup::Tick), 0.5f);
}

bool FFSDSRunnerSetup::Tick(float)
{
	const bool bRunning = Process.Poll();
	const FString& Out = Process.Output();
	if (bRunning)
	{
		const FString Code = RunnerSetup::Match(TEXT("enter the code\\s+([A-Z0-9]{4}-[A-Z0-9]{4})"), Out);
		if (!Code.IsEmpty() && !Out.Contains(TEXT("signed in as ")))
		{
			Note = FString::Printf(TEXT("Type %s at %s to register this PC."), *Code, RunnerSetup::GitHubDevice);
			if (!bOpenedGitHub) FPlatformProcess::LaunchURL(RunnerSetup::GitHubDevice, nullptr, nullptr);
			bOpenedGitHub = true;
		}
		else if (!bRemoving)
		{
			Note = TEXT("Installing the runner (a few minutes)...");
		}
		return true;
	}
	if (Process.ExitCode() == 0)
	{
		if (bRemoving) IFileManager::Get().Delete(*RunnerSetup::ConfigFile());
		Done(bRemoving ? TEXT("This PC is no longer a runner.")
			: TEXT("Ready: this PC is a runner that only you can send jobs to. It runs in the background, with nothing to keep open."), false);
		// the installer registers it for its owner alone
		if (!bRemoving && (bTeam || !bTakes[0] || bTakes[1] || bTakes[2])) Apply(ApplyWith);
		return false;
	}
	// The script says why as "stopped: ..." (Python or Git missing, already a runner).
	FString Why = RunnerSetup::Match(TEXT("stopped: ([^\\r\\n]+)"), Out);
	if (Why.IsEmpty()) Why = Process.LastLine();
	// Whatever printed it, the install token stays off the screen.
	const FString Token = RunnerSetup::Match(TEXT("(bwi_[A-Za-z0-9_\\-]+)"), Why);
	if (!Token.IsEmpty()) Why.ReplaceInline(*Token, TEXT("..."));
	Done(Why, true);
	return false;
}

void FFSDSRunnerSetup::Done(const FString& Text, bool bError)
{
	Note = Text;
	bFailed = bError;
	bBusy = false;
}
