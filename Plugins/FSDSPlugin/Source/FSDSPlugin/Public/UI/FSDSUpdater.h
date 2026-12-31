#pragma once

#include "CoreMinimal.h"
#include "Containers/Ticker.h"

class FFSDSStackStarter;
class FJsonObject;

/**
 * The sim updates itself from the builds published on the repo's GitHub
 * Releases (tools/publish_build.sh): the menu's Releases page.
 *
 * Two channels: Stable, the tagged releases (vX.Y.Z), and Latest, the
 * rolling `latest-dev` pre-release of the last build of dev. Each OS takes
 * its own zip: Stable is the newest version whose release has this OS's zip
 * (Linux is published first; Windows and macOS follow when someone builds
 * them). The repo is public, so checks need no
 * sign-in; when GitHub refuses one (60 an hour per network without a token),
 * it asks git for its GitHub login (`git credential fill`) and tries again.
 * $IFSSIM_GITHUB_TOKEN also works.
 *
 * A build knows what it is from build.json next to IFSSIM.exe (written by
 * package_windows.sh). A newer build is one published after this build's
 * commit, and with another version (Stable) or commit (Latest).
 *
 * Windows only: an update downloads the zip next to the sim's folder, then
 * a PowerShell helper waits for the sim to close, checks the checksum,
 * unzips, keeps the old folder as <folder>-previous (Back to the previous
 * build), carries over the user's settings.json and tracks, and starts the
 * new sim.
 */
class FSDSPLUGIN_API FFSDSUpdater
{
public:
	enum class EChannel : uint8 { Stable = 0, Latest = 1 };
	enum class EState : uint8 { Idle, NoBuildInfo, SigningIn, Checking, UpToDate, Available, Downloading, Failed };

	static FFSDSUpdater& Get();

	/** Reads build.json and the channel, and checks quietly (no login prompt). */
	void Init();
	void Shutdown();

	EChannel GetChannel() const { return Channel; }
	void SetChannel(EChannel InChannel);

	/** Ask GitHub. Interactive: if GitHub refuses, git may open the browser to sign in. */
	void Check(bool bInteractive);
	/** Download the newer build, then hand over to the helper and quit. */
	void Update();
	/** Download and install that release, whether newer than this one or not. */
	void Install(const FString& Tag);
	bool CanRollBack() const;

	// --- the stack in step with the sim ---------------------------------
	// The sim talks to the bridge, so the team's code the stack is built
	// from should be the commit this build came from. Only ever offered:
	//  - the IFSSIM part moves (fast-forward) only when it's clean and on
	//    dev or no branch;
	//  - the pipeline (the submodule) moves with it only when untouched:
	//    on the commit the repo records, no branch of its own, no changes.
	//    Pipeline work is never moved.
	// Anything else just gets a warning.

	enum class EStack : uint8 { Unknown, Checking, InStep, Newer, Behind, Differs, Moving, Failed };
	/** Compare the team's code with this build's commit (git fetch first when Fetch). */
	void CheckStack(bool bFetch);
	/** Behind: move the code forward to this build's commit, then rebuild (OnStackMoved). */
	void MatchStack();
	EStack GetStackState() const { return StackState; }
	bool CanMatchStack() const { return StackState == EStack::Behind; }
	FString StackText() const { return StackStatus; }
	/** The menu's Rebuild pipeline, run once the code has moved. */
	void SetOnStackMoved(TFunction<void()> InOnStackMoved) { OnStackMoved = MoveTemp(InOnStackMoved); }
	/** Swap back to <folder>-previous and restart. */
	void RollBack();

	EState GetState() const { return State; }
	bool HasUpdate() const { return State == EState::Available; }
	/** The channel's newest build is another one, though not newer than this:
	 *  Update() installs it too. */
	bool CanSwitch() const { return State == EState::UpToDate && bOtherBuild; }
	FString FoundTag() const { return Found.Tag; }
	/** This build, as shown in Settings. */
	FString CurrentText() const;
	/** What the updater is doing or found. */
	FString StatusText() const { return Status; }

	// --- for the Releases page --------------------------------------------
	/** This build's commit and date; empty without a build.json. */
	FString BuildCommit() const { return Build.bValid ? Build.Commit : FString(); }
	FString BuildVersion() const { return Build.bValid ? Build.Version : FString(); }
	FDateTime BuildTime() const { return Build.CommitTime; }
	/** GET the repo's GitHub API (Path after /repos/isc-fs/IFSSIM), with the token if there is one.
	 *  Done gets the HTTP code (0: not reached) and the body; not called after Shutdown. */
	void GithubGet(const FString& Path, TFunction<void(int32, const FString&)> Done);
	/** "Windows", "macOS" or "Linux", and the end of this OS's zip name. */
	static const TCHAR* PlatformName();
	/** The commit a zip's name carries (IFSSIM-v1.1.0-3f2a91c0-Linux-x64.zip); empty for a stable zip. */
	static FString AssetCommit(const FString& AssetName);

private:
	struct FBuildInfo
	{
		bool bValid = false;
		FString Version;
		FString Commit;
		FDateTime CommitTime;
	};
	struct FRelease
	{
		FString Name;
		FString Tag;
		FDateTime Published;
		FString AssetName;
		FString AssetUrl;
		int64 AssetSize = 0;
		FString ChecksumUrl;
	};

	bool Tick(float DeltaTime);
	void AskToken(bool bInteractive);
	void FetchRelease();
	void OnRelease(const FString& Body, int32 Code);
	/** A release from GitHub's JSON, with this OS's zip and its .sha256 if it has them. */
	static FRelease ReadRelease(const FJsonObject& Obj);
	void Download(const FString& Url, bool bWithAuth);
	void FetchChecksumThenHandOver();
	void HandOver(const FString& Sha256);
	/** The helper (update.ps1), written next to the sim's folder. */
	bool WriteHelper(FString& OutPath) const;
	void Fail(const FString& Msg);

	/** The sim's folder (the one with IFSSIM.exe). */
	static FString SimDir();

	FBuildInfo Build;
	EChannel Channel = EChannel::Stable;
	EState State = EState::Idle;
	FString Status;
	FString Token;
	FRelease Found;
	FString ZipPath;
	/** How the last update or rollback went, shown with the first check. */
	FString Note;
	bool bOtherBuild = false;

	/** The git helper (stack.ps1): Mode check prints JSON, apply moves the code. */
	bool RunStackHelper(const FString& Mode, bool bFetch, bool bPipeline);
	void OnStackChecked();
	EStack StackState = EStack::Unknown;
	FString StackStatus;
	FString StackRepo;
	bool bMovePipeline = false;
	TSharedPtr<FFSDSStackStarter> StackProc;
	TFunction<void()> OnStackMoved;
	int64 Received = 0;

	TSharedPtr<FFSDSStackStarter> Proc;
	bool bTokenInteractive = false;
	/** A refused check already asked git for a login: the next refusal fails. */
	bool bTriedSignIn = false;
	FTSTicker::FDelegateHandle TickHandle;
	/** Gone with Shutdown: HTTP replies check it. */
	TSharedPtr<bool> Alive;
};
