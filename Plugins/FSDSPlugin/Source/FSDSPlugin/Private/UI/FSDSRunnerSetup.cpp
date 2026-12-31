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

void FFSDSRunnerSetup::SetForTeam(const TSharedPtr<FFSDSMissionControlClient>& Client, bool bInTeam)
{
	bTeam = bInTeam;
	const int32 Id = RunnerSetup::RunnerId();
	if (Id <= 0 || !Client.IsValid()) return;   // applied once registered
	const TSharedPtr<FJsonObject> Body = MakeShared<FJsonObject>();
	Body->SetStringField(TEXT("access"), bInTeam ? TEXT("team") : TEXT("owner"));
	Client->Post(FString::Printf(TEXT("/api/bench/benchweb/runners/%d/access"), Id), Body, [this, bInTeam](const FFSDSMcReply& R)
	{
		if (!R.Ok())
		{
			bTeam = !bInTeam;
			Note = R.Reached() ? R.Error : FString(TEXT("Mission Control's backend isn't running"));
			bFailed = true;
			return;
		}
		Note = bInTeam ? TEXT("The whole team can now send jobs to this PC.") : TEXT("Only you can send jobs to this PC.");
		bFailed = false;
	});
}

void FFSDSRunnerSetup::Refresh(const TSharedPtr<FFSDSMissionControlClient>& Client)
{
	const int32 Id = RunnerSetup::RunnerId();
	if (Id <= 0 || bBusy || !Client.IsValid()) return;
	Client->Get(TEXT("/api/bench/benchweb/runners"), [this, Id](const FFSDSMcReply& R)
	{
		const TSharedPtr<FJsonObject> O = R.Object();
		const TArray<TSharedPtr<FJsonValue>>* List = nullptr;
		if (!R.Ok() || !O.IsValid() || !O->TryGetArrayField(TEXT("runners"), List)) return;
		for (const TSharedPtr<FJsonValue>& V : *List)
		{
			const TSharedPtr<FJsonObject>* RO = nullptr;
			int32 Found = 0;
			FString Access;
			if (V.IsValid() && V->TryGetObject(RO) && (*RO)->TryGetNumberField(TEXT("id"), Found) && Found == Id
				&& (*RO)->TryGetStringField(TEXT("access"), Access)) bTeam = Access == TEXT("team");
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
		if (!bRemoving && bTeam) SetForTeam(ApplyWith, true);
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
